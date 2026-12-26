// ЫвакОС - старые двоичные файлы Office 97-2003: .doc, .xls, .ppt.
// По описаниям MS-DOC, MS-XLS и MS-PPT, только чтение текста и основного оформления.
#include "parts.hpp"
#include "cfb.hpp"

namespace yvak::doc {
namespace {

// ---- .doc ----

struct Chp { u8 flags = 0, color = 0; u16 half = 24; };
struct Pap { u8 jc = 0; u16 istd = 0, ilfo = 0; bool inTable = false, rowEnd = false; };

struct Doc {
    Vec<u8> w, tb;
    // Кусок текста: символы [cp0, cp1) лежат в файле с fc по 1 или 2 байта.
    struct Piece { u32 cp0, cp1, fc; bool wide; }; Vec<Piece> pc;
    u32 chpFc = 0, chpN = 0, papFc = 0, papN = 0;

    Vec<u8> numbered;        // по номеру списка (ilfo): с цифрами он или с точками
    void readLists() {
        u32 lst = rd32(w.data() + 0x2E2), ll = rd32(w.data() + 0x2E6), lfo = rd32(w.data() + 0x2EA), fl = rd32(w.data() + 0x2EE);
        if (ll < 2 || fl < 4 || (u64)lst + ll > tb.size() || (u64)lfo + fl > tb.size()) return;
        struct L { u32 id; bool num; };
        Vec<L> all; const u8* t = tb.data(); u32 cnt = rd16(t + lst);
        u64 at = (u64)lst + 2 + cnt * 28u;
        if (at > tb.size()) return;
        for (u32 i = 0; i < cnt; ++i) {
            const u8* f = t + lst + 2 + i * 28u;
            for (int k = 0, levels = f[26] & 1 ? 1 : 9; k < levels; ++k) {      // уровни лежат подряд, каждый своей длины
                if (at + 28 > tb.size()) return;
                const u8* v = t + at;
                if (!k) all.push({ rd32(f), v[4] != 23 && v[4] != 255 });
                at += 28u + v[24] + v[25];
                if (at + 2 > tb.size()) return;
                at += 2u + rd16(t + at) * 2u;
            }
        }
        u32 n = rd32(t + lfo);
        if (n > (fl - 4) / 16) n = (fl - 4) / 16;
        for (u32 i = 0; i < n; ++i) {
            u8 on = 0; u32 id = rd32(t + lfo + 4 + i * 16);
            for (u64 k = 0; k < all.size(); ++k) if (all[k].id == id) on = all[k].num;
            numbered.push(on);
        }
    }
    // Найти в PlcfBte страницу свойств для места fc, в ней запись. Границы участка в lo, hi.
    const u8* fkp(u32 plc, u32 n, u32 fc, bool chp, u32& lo, u32& hi) const {
        lo = fc; hi = fc + 1;
        if (!n || (u64)plc + n * 8 + 4 > tb.size()) return nullptr;
        const u8* t = tb.data() + plc; u32 a = 0, b = n;
        while (a + 1 < b) { u32 m = (a + b) / 2; if (rd32(t + m * 4) <= fc) a = m; else b = m; }
        u64 at = (u64)(rd32(t + (n + 1) * 4 + a * 4) & 0x3FFFFF) * 512;
        if (at + 512 > w.size()) return nullptr;
        const u8* p = w.data() + at; u32 cnt = p[511]; u32 rec = chp ? 1 : 13;
        if (!cnt || (cnt + 1) * 4 + cnt * rec > 511) return nullptr;
        for (u32 i = 0; i < cnt; ++i) {
            lo = rd32(p + i * 4); hi = rd32(p + i * 4 + 4);
            if (fc < lo || fc >= hi) continue;
            u32 o = p[(cnt + 1) * 4 + i * rec] * 2u;
            return o && o < 511 ? p + o : nullptr;
        }
        lo = fc; hi = fc + 1;
        return nullptr;
    }
    // Пройти список изменений (sprm). fn(код, данные, длина).
    template <typename F> static void sprms(const u8* p, const u8* e, F&& fn) {
        while (e - p >= 2) {
            u16 op = rd16(p); p += 2; static constexpr u8 LEN[8] = { 1, 1, 2, 4, 2, 2, 0, 3 }; u32 l = LEN[op >> 13];
            if ((op >> 13) == 6) { if (p >= e) return; if (op == 0xD608 || op == 0xD606) { if (e - p < 2) return; l = rd16(p) + 1u; } else l = p[0] + 1u; }
            if ((u64)(e - p) < l) return;
            fn(op, p, l); p += l;
        }
    }
    Chp chpAt(u32 fc, u32& lo, u32& hi) const {
        Chp c; const u8* p = fkp(chpFc, chpN, fc, true, lo, hi); if (!p) return c;
        u32 cb = p[0]; u64 room = (u64)(w.data() + w.size() - p); if (cb + 1 > room) return c;
        static constexpr u8 ICO[17] = { 0, 0, C_BLUE, C_BLUE, C_GREEN, C_PINK, C_RED, C_YELLOW, 0, C_BLUE, C_BLUE, C_GREEN, C_VIOLET, C_RED, C_YELLOW, C_DIM, C_DIM };
        sprms(p + 1, p + 1 + cb, [&](u16 op, const u8* d, u32) {
            bool on = d[0] == 1 || d[0] == 0x81;
            if (op == 0x0835) { if (on) c.flags |= F_BOLD; } else if (op == 0x0837 || op == 0x2A53) { if (on) c.flags |= F_STRIKE; } else if (op == 0x2A3E) { if (d[0]) c.flags |= F_UNDER; }
            else if (op == 0x4A43) c.half = rd16(d); else if (op == 0x2A42) c.color = d[0] < 17 ? ICO[d[0]] : 0;
            else if (op == 0x6870) c.color = d[3] ? 0 : nearColor((u32)(d[0] << 16 | d[1] << 8 | d[2]));
        });
        return c;
    }
    Pap papAt(u32 fc, u32& lo, u32& hi) const {
        Pap a; const u8* p = fkp(papFc, papN, fc, false, lo, hi); if (!p) return a;
        const u8* e = w.data() + w.size(); u32 cb = p[0] * 2u; ++p; if (!cb) { if (p >= e) return a; cb = p[0] * 2u; ++p; } else --cb;
        if (cb < 2 || (u64)(e - p) < cb) return a;
        a.istd = rd16(p);
        sprms(p + 2, p + cb, [&](u16 op, const u8* d, u32) { if (op == 0x2403 || op == 0x2461) a.jc = d[0]; else if (op == 0x2416) a.inTable = d[0]; else if (op == 0x2417) a.rowEnd = d[0]; else if (op == 0x460B) a.ilfo = rd16(d); });
        return a;
    }
};
}

bool readDoc(Ctx& c, const u8* d, u64 n) {
    Cfb f; Doc x; if (!f.open(d, n) || !f.stream("WordDocument", x.w) || x.w.size() < 0x2F2) return false;
    c.r.kind = "Word 97-2003"; const u8* w = x.w.data(); u16 flags = rd16(w + 10);
    if (rd16(w) != 0xA5EC) { c.r.error = "Этот файл сделан в Word 95 или раньше, такие не читаю."; return false; }
    if (flags & 0x100) { c.r.error = "Документ под паролем."; return false; }
    if (!f.stream(flags & 0x200 ? "1Table" : "0Table", x.tb)) return false;
    u32 ccp = rd32(w + 0x4C), clx = rd32(w + 0x1A2), lcb = rd32(w + 0x1A6);
    x.chpFc = rd32(w + 0xFA); x.papFc = rd32(w + 0x102); u32 cl = rd32(w + 0xFE), pl = rd32(w + 0x106); x.chpN = cl >= 12 ? (cl - 4) / 8 : 0; x.papN = pl >= 12 ? (pl - 4) / 8 : 0;
    if ((u64)clx + lcb > x.tb.size()) return false;
    const u8* p = x.tb.data() + clx; const u8* e = p + lcb;
    while (e - p >= 3 && *p == 1) { u32 l = rd16(p + 1); if ((u64)(e - p) < l + 3) return false; p += 3 + l; }
    if (e - p < 5 || *p != 2) return false;
    u32 plc = rd32(p + 1); p += 5; if (plc > (u64)(e - p) || plc < 16) return false;
    u32 cnt = (plc - 4) / 12;
    for (u32 i = 0; i < cnt; ++i) { u32 fc = rd32(p + (cnt + 1) * 4 + i * 8 + 2); bool wide = !(fc & 0x40000000); u32 a = rd32(p + i * 4), b = rd32(p + i * 4 + 4); fc &= 0x3FFFFFFF; if (b > a) x.pc.push({ a, b, wide ? fc : fc / 2, wide }); }

    x.readLists();
    Rich cell; Rich* o = &c.o; Table* tab = nullptr; Vec<u8> field; u64 pStart = 0; u32 clo = 1, chi = 0, plo = 1, phi = 0; Chp ch; Pap pa; u32 high = 0;
    auto closeTable = [&]() { if (!tab) return; o = &c.o; drawTable(c, *tab); tab->~Table(); heap::kfree(tab); tab = nullptr; cell.cut(0); pStart = o->size(); };
    for (u64 k = 0; k < x.pc.size() && !c.o.full; ++k) {
        const Doc::Piece& q = x.pc[k];
        for (u32 cp = q.cp0; cp < q.cp1 && cp < ccp && !c.o.full; ++cp) {
            u64 fc = q.fc + (u64)(cp - q.cp0) * (q.wide ? 2 : 1);
            if (fc + 2 > x.w.size()) break;
            u32 u = q.wide ? rd16(w + fc) : byteToCp(1252, w[fc]);
            if (fc < clo || fc >= chi) ch = x.chpAt((u32)fc, clo, chi);
            if (fc < plo || fc >= phi) {
                pa = x.papAt((u32)fc, plo, phi);
                if (pa.inTable && !tab) { o->para(); void* m = heap::kmalloc(sizeof(Table)); if (!m) return false; tab = new (m) Table(); cell.cut(0); o = &cell; } else if (!pa.inTable) closeTable();
            }
            if (u == 0x13) { field.push(1); continue; }
            if (u == 0x14) { if (field.size()) field[field.size() - 1] = 0; continue; }
            if (u == 0x15) { if (field.size()) field.cut(field.size() - 1); continue; }
            bool hidden = false; for (u64 i = 0; i < field.size(); ++i) if (field[i]) hidden = true;
            if (hidden) continue;
            u8 para = pa.jc == 1 ? P_CENTER : pa.jc == 2 ? P_RIGHT : 0; if (pa.istd >= 1 && pa.istd <= 9) para |= headPara(pa.istd); else if (pa.ilfo && pa.ilfo < 2047) para |= (u8)(pa.ilfo <= x.numbered.size() && x.numbered[pa.ilfo - 1] ? P_NUM : P_BULLET);
            Fmt fm; fm.flags = ch.flags; fm.color = ch.color; int px = ch.half * 2 / 3; fm.size = (u8)(px < 11 ? 11 : px > 44 ? 44 : px); fm.para = para; o->f = fm;
            if (u == 7) {
                if (!tab) continue;
                if (pa.rowEnd) { tab->endRow(); cell.cut(0); continue; }
                tab->cell(cell.text(), cell.size(), cell.size() && (cell.fmt()[0].flags & F_BOLD), cell.size() && (cell.fmt()[0].para & 3) == P_RIGHT); cell.cut(0); continue;
            }
            if (u == 13) { o->nl(); if (!tab) { o->setPara(pStart < o->size() ? pStart : o->size(), para); pStart = o->size(); } continue; }
            if (u == 11) { o->nl(); continue; }
            if (u == 12) { o->para(); continue; }
            if (u == 0x1E) { o->put("-"); continue; }
            if (u < 32 && u != 9) continue;
            if (u >= 0xD800 && u < 0xDC00) { high = u; continue; }
            if (u >= 0xDC00 && u < 0xE000) { if (high) o->cp(0x10000 + ((high - 0xD800) << 10) + (u - 0xDC00)); high = 0; continue; }
            if (u >= 0xF000 && u < 0xF100) u = 0x2022;                 // значки шрифта Symbol
            o->cp(u);
        }
    }
    closeTable();
    return true;
}

// ---- .xls ----

namespace {
// Записи BIFF подряд. SST бывает разрезана на CONTINUE, поэтому строки читаются отдельно.
struct Biff {
    const u8* d; u64 n, at = 0; u16 id = 0; const u8* b = nullptr; u32 len = 0;
    bool next() { if (at + 4 > n) return false; id = rd16(d + at); len = rd16(d + at + 2); b = d + at + 4; if (at + 4 + len > n) return false; at += 4 + len; return true; }
};

struct SstReader {
    Biff& f; const u8* p; const u8* e; bool ok = true;
    // Перейти в следующую запись CONTINUE.
    bool more() { if (f.at + 4 > f.n || rd16(f.d + f.at) != 0x3C || !f.next()) return ok = false; p = f.b; e = f.b + f.len; return true; }
    bool byte(u8& v) { while (p >= e) if (!more()) return false; v = *p++; return true; }
    bool word(u16& v) { u8 a, b; if (!byte(a) || !byte(b)) return false; v = (u16)(a | b << 8); return true; }
    void skip(u64 k) { while (k && ok) { if (p >= e && !more()) return; u64 s = (u64)(e - p) < k ? (u64)(e - p) : k; p += s; k -= s; } }
    bool str(Text& out) {
        u16 cch, runs = 0; u8 fl; if (!word(cch) || !byte(fl)) return false;
        u32 ext = 0; if (fl & 8) word(runs); if (fl & 4) { u16 a, b; word(a); word(b); ext = a | (u32)b << 16; }
        u32 hi = 0;
        for (u32 i = 0; i < cch; ++i) {
            // На стыке записей идёт новый байт флага: ширина букв могла смениться.
            if (p >= e) { if (!more() || p >= e) return false; fl = (u8)((fl & ~1) | (*p++ & 1)); }
            u32 u; if (fl & 1) { u16 v; if (!word(v)) return false; u = v; } else { u8 v; if (!byte(v)) return false; u = v; }
            if (u >= 0xD800 && u < 0xDC00) { hi = u; continue; } if (u >= 0xDC00 && u < 0xE000) { if (hi) out.cp(0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00)); hi = 0; continue; }
            out.cp(u);
        }
        skip((u64)runs * 4 + ext);
        return ok;
    }
};
// Короткая строка внутри записи: длина 1 или 2 байта, в BIFF8 ещё байт ширины.
void inlineStr(const u8* p, const u8* e, bool wideLen, bool biff8, int cp, Text& out) {
    if (e - p < (wideLen ? 3 : 2)) return;
    u32 n = wideLen ? rd16(p) : p[0]; p += wideLen ? 2 : 1; bool wide = false; if (biff8) wide = *p++ & 1;
    for (u32 i = 0; i < n && e - p >= (wide ? 2 : 1); ++i) { out.cp(wide ? rd16(p) : biff8 ? p[0] : byteToCp(cp, p[0])); p += wide ? 2 : 1; }
}
double f64le(const u8* p) { double v; memcpy(&v, p, 8); return v; }
double rk(u32 v) { double r; if (v & 2) r = (double)((i32)v >> 2); else { u64 b = (u64)(v & 0xFFFFFFFC) << 32; memcpy(&r, &b, 8); } return v & 1 ? r / 100 : r; }
}

bool readXls(Ctx& c, const u8* d, u64 n) {
    Cfb f; Vec<u8> s; if (!f.open(d, n) || !(f.stream("Workbook", s) || f.stream("Book", s))) return false;
    c.r.kind = "Excel 97-2003";
    struct Sheet { u32 pos; u8 kind; u32 name, len; }; struct Fm { u16 id; u32 at; }; Vec<Sheet> sh; Vec<u16> xf; Vec<Fm> fm; Vec<u32> strs; Text pool, names, codes; bool b8 = true, d1904 = false; int cp = 1251;
    Biff b{ s.data(), s.size() }; if (!b.next() || b.id != 0x809 || b.len < 4) return false; b8 = rd16(b.b) == 0x600;
    while (b.next() && b.id != 0x0A) {
        if (b.id == 0x2F) { c.r.error = "Таблица под паролем."; return false; }
        if (b.id == 0x42 && b.len >= 2) { int v = rd16(b.b); if (v == 1251 || v == 1252 || v == 866) cp = v; }
        else if (b.id == 0x22 && b.len >= 2) d1904 = rd16(b.b) == 1;
        else if (b.id == 0x85 && b.len > 7) { Sheet x{ rd32(b.b), b.b[5], (u32)names.size(), 0 }; inlineStr(b.b + 6, b.b + b.len, false, b8, cp, names); x.len = (u32)names.size() - x.name; sh.push(x); }
        else if (b.id == 0xE0 && b.len >= 4) xf.push(rd16(b.b + 2));
        else if (b.id == 0x41E && b.len > 4) { fm.push({ rd16(b.b), (u32)codes.size() }); inlineStr(b.b + 2, b.b + b.len, b8, b8, cp, codes); codes.push(0); }
        else if (b.id == 0xFC && b.len >= 8) { u32 cnt = rd32(b.b + 4); SstReader r{ b, b.b + 8, b.b + b.len }; for (u32 i = 0; i < cnt && r.ok; ++i) { strs.push((u32)pool.size()); if (!r.str(pool)) break; } strs.push((u32)pool.size()); }
    }
    for (u64 i = 0; i < sh.size() && !c.o.full; ++i) {
        if (sh[i].kind || sh[i].pos >= s.size()) continue;
        // Записи бывают не по порядку колонок, поэтому сначала собираем ячейки строки.
        Table t; t.grid = false; t.maxWidth = SHEET_WIDTH; Biff r{ s.data(), s.size() }; r.at = sh[i].pos; int waitRow = -1, waitCol = 0; int depth = 0; bool any = false;
        auto put = [&](int row, int col, const Text& v, bool right) { if (row < t.row() || (row == t.row() && col < t.col())) return; t.rowTo(row); t.skipTo(col); t.cell(v.data(), v.size(), false, right); if (v.size()) any = true; };
        auto num = [&](int row, int col, u16 x, double v) { Text o; int id = x < xf.size() ? xf[x] : 0; const char* code = nullptr; for (u64 q = 0; q < fm.size(); ++q) if (fm[q].id == id) code = codes.c() + fm[q].at; formatCell(v, id, code, d1904, o); put(row, col, o, true); };
        while (r.next()) {
            const u8* q = r.b; u32 l = r.len;
            if (r.id == 0x809) { ++depth; continue; }                   // внутри листа бывает вложенная диаграмма
            if (r.id == 0x0A) { if (--depth <= 0) break; continue; }
            if (depth > 1) continue;
            if (r.id == 0xFD && l >= 10) { u32 k = rd32(q + 6); Text o; if ((u64)k + 1 < strs.size()) o.add(pool.data() + strs[k], strs[k + 1] - strs[k]); put(rd16(q), rd16(q + 2), o, false); }
            else if (r.id == 0x203 && l >= 14) num(rd16(q), rd16(q + 2), rd16(q + 4), f64le(q + 6));
            else if (r.id == 0x27E && l >= 10) num(rd16(q), rd16(q + 2), rd16(q + 4), rk(rd32(q + 6)));
            else if (r.id == 0xBD && l >= 6) { for (u32 k = 0; 4 + k * 6 + 6 <= l - 2; ++k) num(rd16(q), rd16(q + 2) + (int)k, rd16(q + 4 + k * 6), rk(rd32(q + 6 + k * 6))); }
            else if (r.id == 0x204 && l >= 8) { Text o; inlineStr(q + 6, q + l, true, b8, cp, o); put(rd16(q), rd16(q + 2), o, false); }
            else if (r.id == 0x205 && l >= 8) { Text o; if (q[7]) o.add(q[6] == 7 ? "#ДЕЛ/0!" : q[6] == 0x2A ? "#Н/Д" : q[6] == 0x17 ? "#ССЫЛКА!" : q[6] == 0x1D ? "#ИМЯ?" : "#ЗНАЧ!"); else o.add(q[6] ? "ИСТИНА" : "ЛОЖЬ"); put(rd16(q), rd16(q + 2), o, false); }
            else if (r.id == 6 && l >= 14) {
                if (rd16(q + 12) != 0xFFFF) num(rd16(q), rd16(q + 2), rd16(q + 4), f64le(q + 6));
                else if (q[6] == 0) { waitRow = rd16(q); waitCol = rd16(q + 2); }          // строка придёт следующей записью
                else if (q[6] == 1) { Text o; o.add(q[8] ? "ИСТИНА" : "ЛОЖЬ"); put(rd16(q), rd16(q + 2), o, false); }
                else if (q[6] == 2) { Text o; o.add(q[8] == 7 ? "#ДЕЛ/0!" : "#ЗНАЧ!"); put(rd16(q), rd16(q + 2), o, false); }
            }
            else if (r.id == 0x207 && waitRow >= 0) { Text o; inlineStr(q, q + l, true, b8, cp, o); put(waitRow, waitCol, o, false); waitRow = -1; }
        }
        c.o.gap(); c.o.f = Fmt{}; c.o.f.para = headPara(2); c.o.put(names.data() + sh[i].name, sh[i].len); c.o.nl(); c.o.f = Fmt{};
        if (!any) { c.o.f.color = C_DIM; c.o.put("Лист пустой\n"); } else drawTable(c, t);
    }
    return sh.size() > 0;
}

// ---- .ppt ----

namespace {
struct Ppt {
    Ctx& c; int slides = 0;
    // Текст слайдов лежит в двух местах: общим списком (так пишет PowerPoint) и в самих
    // фигурах слайда (так пишет LibreOffice). Берём список, а чего в нём нет - из фигур.
    struct Piece { int slide; u8 type; u32 at, len; }; Vec<Piece> list, own; Text pool;

    void atom(Vec<Piece>& to, int slide, u8 type, u16 id, const u8* p, u32 l) {
        Piece x{ slide, type, (u32)pool.size(), 0 };
        if (id == 4000) for (u32 i = 0; i + 1 < l; i += 2) { u32 u = rd16(p + i); pool.cp(u == 13 || u == 11 ? '\n' : u); }
        else for (u32 i = 0; i < l; ++i) pool.cp(p[i] == 13 || p[i] == 11 ? '\n' : p[i]);
        x.len = (u32)pool.size() - x.at; if (x.len) to.push(x);
    }
    void walk(const u8* p, const u8* e, int mode, int& slide, u8& type, int depth) {
        while (e - p >= 8 && depth < 24) {
            u16 ver = rd16(p), id = rd16(p + 2); u32 l = rd32(p + 4); p += 8; if (l > (u64)(e - p)) l = (u32)(e - p);
            if (id == 0xF9F && l >= 4) type = p[0];
            else if (id == 0x3F3) { if (mode == 1) { ++slide; type = 4; } }
            else if (id == 4000 || id == 4008) { if (mode) atom(mode == 1 ? list : own, slide, type, id, p, l); }
            else if ((ver & 15) == 15) {
                if (id == 0xFF0) { int m = (ver >> 4) == 0 ? 1 : 0, s = 0; if (m) walk(p, p + l, 1, s, type, depth + 1); }
                else if (id == 0x3EE) { int s = ++slides; u8 t = 4; walk(p, p + l, 2, s, t, depth + 1); }
                else if (id != 0x3F8 && id != 0x3F0 && id != 0xFC9) walk(p, p + l, mode, slide, type, depth + 1);
            }
            p += l;
        }
    }
    void show(const Vec<Piece>& v, int s, bool title, bool& any) {
        for (u64 i = 0; i < v.size(); ++i) {
            if (v[i].slide != s) continue;
            bool t = v[i].type == 0 || v[i].type == 6; if (t != title) continue;
            const char* q = pool.data() + v[i].at; u32 l = v[i].len;
            // Заготовки "Номер слайда" и дата приходят звёздочкой.
            if (l == 1 && *q == '*') continue;
            if (title) { if (any) c.o.put(" "); for (u32 k = 0; k < l; ++k) c.o.put(q[k] == '\n' ? " " : q + k, 1); }
            else { c.o.f = Fmt{}; if (v[i].type == 1 || v[i].type == 7 || v[i].type == 8) c.o.f.para = P_BULLET; c.o.put(q, l); c.o.para(); }
            any = true;
        }
    }
};
}

bool readPpt(Ctx& c, const u8* d, u64 n) {
    Cfb f; Vec<u8> s; if (!f.open(d, n) || !f.stream("PowerPoint Document", s)) return false;
    c.r.kind = "PowerPoint 97-2003"; Ppt p{ c, 0, {}, {}, {} }; int sl = 0; u8 type = 4; p.walk(s.data(), s.data() + s.size(), 0, sl, type, 0);
    int total = p.slides; for (u64 i = 0; i < p.list.size(); ++i) if (p.list[i].slide > total) total = p.list[i].slide;
    for (int k = 1; k <= total && !c.o.full; ++k) {
        bool inList = false; for (u64 i = 0; i < p.list.size(); ++i) if (p.list[i].slide == k) inList = true;
        c.o.gap(); c.o.f = Fmt{}; c.o.f.para = headPara(2); bool any = false, body = false;
        u64 at = c.o.size(); Text h; h.num(k); h.add(". "); c.o.put(h.data(), h.size());
        if (inList) p.show(p.list, k, true, any);
        if (!any) p.show(p.own, k, true, any);
        if (!any) { c.o.cut(at); h.clear(); h.add("Слайд "); h.num(k); c.o.put(h.data(), h.size()); }
        c.o.nl();
        if (inList) p.show(p.list, k, false, body);
        p.show(p.own, k, false, body);
    }
    return total > 0;
}
}
