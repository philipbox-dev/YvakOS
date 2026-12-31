// ЫвакОС - сенсорный экран и абсолютные указатели по USB HID.
//
// Разбирает описание отчётов (report descriptor) и находит в нём:
//   - дигитайзер (страница 0x0D, Touch Screen или Pen): пальцы с признаком касания (Tip
//     Switch), номером касания (Contact ID), координатами X и Y с их пределами, число
//     касаний в отчёте (Contact Count) и переключатель режима (Device Mode, 0x52):
//     многие панели, пока им не скажешь "multitouch", шлют только эмуляцию мыши;
//   - абсолютный указатель (X и Y без флага Relative, как usb-tablet в QEMU и мышиный
//     интерфейс панелей): координаты, кнопки, колесо.
// Отчёт переводится в точки 0..65535 по всему диапазону устройства.
//
// Здесь только разбор байтов: проверяет тест на хосте (test_hidtouch).
#pragma once
#include "../types.h"

namespace yvak::hidtouch {
constexpr int MAX_CONTACTS = 10;
constexpr int MAX_REPORT_IDS = 256;

// До SET_CONFIGURATION знаем только длины описаний. На Мостехе первый HID
// короткий (112 байт), а сенсор на втором (1076). Кнопки гарнитуры короче.
template<class HidIf>
inline bool preferHidOverMic(const HidIf* hids, int count) {
    for (int i = 0; i < count; ++i)
        if (hids[i].repLen >= 128) return true;
    return false;
}

struct Field { int bit = -1, size = 0; i32 min = 0, max = 0; };

struct Contact {
    Field tip, id, x, y;
};

// Перо: отдельная коллекция со своим номером отчёта. У панелей бывает два пера сразу.
constexpr int MAX_PENS = 2;
struct Pen {
    int reportId = -1;
    Field tip, range, x, y;
};

struct Layout {
    bool touch = false;          // дигитайзер с пальцами (или только перо)
    bool pen = false;            // есть перо
    bool absPointer = false;     // абсолютный указатель (планшет, мышиный режим панели)
    int reportId = 0;            // отчёт с касаниями или координатами, 0 - без номера
    Contact c[MAX_CONTACTS];
    int contacts = 0;
    Field count;                 // Contact Count
    Pen pens[MAX_PENS];
    int npens = 0;
    int btnBit = -1;             // кнопки абсолютного указателя, подряд с первой
    Field wheel;
    int modeReportId = -1;       // Feature Device Mode
    Field mode;
    int modeBytes = 0;           // длина этого отчёта Feature без номера
    int maxReportId = -1;        // Feature Contact Count Maximum (его читает Linux при подключении)
    int maxBytes = 0;
    int inBytes = 0;             // длина самого длинного нужного отчёта вместе с номером
    // Запасные пути того же интерфейса. Мостех в одном интерфейсе описывает и сенсор на
    // 4 пальца (отчёт 2), и сенсор на один палец (5), и абсолютную мышь (1), а какой из
    // них шлёт на деле, зависит от режима Android-платы. Раньше брался только отчёт 2,
    // остальное молча выбрасывалось - похоже, отсюда и "сенсор есть, касаний нет".
    struct Extra { int reportId = -1; Contact c[2]; int n = 0; Field count; };
    static constexpr int MAX_EXTRA = 3;
    Extra extra[MAX_EXTRA];
    int nextra = 0;
    int ptrReport = -1;          // абсолютная мышь рядом с сенсором
    Field ptrX, ptrY;
    int ptrBtn = -1;
};

inline i32 bits(const u8* data, int len, int bitOff, int nbits, bool sign) {
    if (bitOff < 0 || nbits <= 0) return 0;
    u32 v = 0;
    for (int i = 0; i < nbits && i < 32; ++i) {
        int bit = bitOff + i;
        if ((bit >> 3) >= len) break;
        if (data[bit >> 3] & (1 << (bit & 7))) v |= (1u << i);
    }
    if (sign && nbits < 32 && (v & (1u << (nbits - 1)))) v |= ~((1u << nbits) - 1u);
    return (i32)v;
}

// Разбор описания. false, если ни касаний, ни абсолютных координат нет.
// Каждая прикладная коллекция (Touch Screen, Pen, мышь) разбирается сама по себе: у
// панелей их в одном интерфейсе несколько (Мостех: сенсор на 6 пальцев, два пера и
// ещё один сенсор на палец), и смешивать их поля нельзя.
inline bool parse(const u8* rp, int len, Layout& out) {
    out = Layout();
    struct Global { u32 page = 0; i32 lmin = 0, lmax = 0; int size = 0, count = 0, id = 0; };
    Global g, stack[4];
    int sp = 0;
    u32 usages[16];
    int nUse = 0;
    u32 uMin = 0, uMax = 0;
    bool range = false;
    int inBits[MAX_REPORT_IDS] = {}, featBits[MAX_REPORT_IDS] = {};
    int depth = 0;

    // Текущая прикладная коллекция.
    enum AppKind { A_NONE, A_TOUCH, A_PEN, A_PAD, A_OTHER };
    AppKind app = A_NONE;
    Contact fingers[MAX_CONTACTS]; int nf = 0, fingerDepth = -1, finger = -1;
    int appReport = 0; Field appCount;
    Pen curPen;
    // Все найденные сенсоры: лучший станет главным, остальные запасными.
    struct Found { Contact c[MAX_CONTACTS]; int n = 0, report = 0; Field count; };
    constexpr int MAX_FOUND = 1 + Layout::MAX_EXTRA;
    Found found[MAX_FOUND]; int nfound = 0;
    bool pointerFieldRel = false, pointerFieldAbs = false;
    Field px, py;
    int pRep = 0, btnRep = -1;

    auto usageAt = [&](int f) -> u32 {
        if (range) { u32 u = uMin + (u32)f; return u > uMax ? uMax : u; }
        if (!nUse) return 0;
        return usages[f < nUse ? f : nUse - 1];
    };
    auto full = [&](u32 u) -> u32 { return u > 0xFFFF ? u : (g.page << 16) | u; };
    auto closeApp = [&]() {
        if (app == A_TOUCH) {
            // Годны только коллекции с касанием и координатами, прочие отбрасываем.
            int good = 0;
            for (int k = 0; k < nf; ++k)
                if (fingers[k].x.bit >= 0 && fingers[k].y.bit >= 0 && fingers[k].tip.bit >= 0) fingers[good++] = fingers[k];
            if (good && nfound < MAX_FOUND) {
                Found& f = found[nfound++];
                f.n = good; f.report = appReport; f.count = appCount;
                for (int k = 0; k < good; ++k) f.c[k] = fingers[k];
            }
        } else if (app == A_PEN) {
            if (curPen.x.bit >= 0 && curPen.y.bit >= 0 && (curPen.tip.bit >= 0 || curPen.range.bit >= 0) && out.npens < MAX_PENS)
                out.pens[out.npens++] = curPen;
        }
        app = A_NONE; nf = 0; finger = -1; fingerDepth = -1; appCount = Field(); curPen = Pen();
    };

    for (int i = 0; i < len;) {
        u8 b = rp[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? rp[i + 1] : 0); continue; }
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = (b >> 4) & 0xF;
        u32 data = 0;
        for (int k = 0; k < sz && i + 1 + k < len; ++k) data |= (u32)rp[i + 1 + k] << (8 * k);
        i32 sdata = sz == 1 ? (i32)(i8)data : sz == 2 ? (i32)(i16)data : (i32)data;
        if (type == 1) {
            switch (tag) {
                case 0: g.page = data; break;
                case 1: g.lmin = sdata; break;
                case 2: g.lmax = (g.lmin >= 0 && sz < 4) ? (i32)data : sdata; break;
                case 7: g.size = (int)data; break;
                case 8: g.id = (int)(data & 0xFF); break;
                case 9: g.count = (int)data; break;
                case 10: if (sp < 4) stack[sp++] = g; break;
                case 11: if (sp > 0) g = stack[--sp]; break;
            }
        } else if (type == 2) {
            if (tag == 0) { if (nUse < 16) usages[nUse++] = full(data); range = false; }
            else if (tag == 1) { uMin = full(data); range = true; }
            else if (tag == 2) { uMax = full(data); range = true; }
        } else if (type == 0) {
            if (tag == 10) {                                // Collection
                u32 u = usageAt(0);
                ++depth;
                if (depth == 1) {
                    closeApp();
                    app = u == 0x000D0004 ? A_TOUCH : u == 0x000D0002 ? A_PEN : u == 0x000D0005 ? A_PAD : A_OTHER;
                    if (app == A_PEN) out.pen = true;
                }
                // Палец: коллекция Finger, а у части рамок (Мостех) только первая так
                // помечена, остальные идут безымянными логическими коллекциями.
                bool fingerLike = u == 0x000D0022 || (u == 0 && depth == 2);
                if (fingerLike && app == A_TOUCH && finger < 0 && nf < MAX_CONTACTS) { finger = nf; fingers[nf++] = Contact(); fingerDepth = depth; }
            } else if (tag == 12) {                         // End Collection
                if (depth == fingerDepth) { finger = -1; fingerDepth = -1; }
                if (depth > 0) --depth;
                if (depth == 0) closeApp();
            } else if (tag == 8 || tag == 11) {             // Input, Feature
                int* off = tag == 8 ? inBits : featBits;
                int base = off[g.id];
                bool isConst = data & 1, relative = data & 4;
                // Тачпад (Precision Touchpad): до смены режима он сам работает мышью из соседней
                // коллекции, а его координаты - не точка экрана.
                if (app == A_PAD) isConst = true;
                for (int f = 0; f < g.count && !isConst; ++f) {
                    u32 u = usageAt(f);
                    int bit = base + f * g.size;
                    Field fld{ bit, g.size, g.lmin, g.lmax };
                    if (tag == 11) {
                        if (u == 0x000D0052) { out.modeReportId = g.id; out.mode = fld; }
                        if (u == 0x000D0055 && out.maxReportId < 0) out.maxReportId = g.id;
                        continue;
                    }
                    if (app == A_TOUCH && finger >= 0) {
                        Contact& c = fingers[finger];
                        if (u == 0x000D0042) c.tip = fld;
                        else if (u == 0x000D0051) c.id = fld;
                        else if (u == 0x00010030) c.x = fld;
                        else if (u == 0x00010031) c.y = fld;
                        if (u == 0x00010030 || u == 0x000D0042) appReport = g.id;
                    } else if (app == A_TOUCH && u == 0x000D0054) {
                        appCount = fld;
                    } else if (app == A_PEN) {
                        if (u == 0x000D0042) curPen.tip = fld;
                        else if (u == 0x000D0032) curPen.range = fld;
                        else if (u == 0x00010030) { curPen.x = fld; curPen.reportId = g.id; }
                        else if (u == 0x00010031) curPen.y = fld;
                    } else if (app != A_TOUCH && app != A_PEN && (u == 0x00010030 || u == 0x00010031)) {
                        if (relative) pointerFieldRel = true;
                        else {
                            pointerFieldAbs = true;
                            if (u == 0x00010030) { px = fld; pRep = g.id; } else py = fld;
                        }
                    } else if ((u >> 16) == 9 && out.btnBit < 0 && app != A_TOUCH && app != A_PEN) {
                        out.btnBit = bit; btnRep = g.id;
                    } else if (u == 0x00010038 && app != A_TOUCH && app != A_PEN) {
                        out.wheel = fld;
                    }
                }
                off[g.id] += g.count * g.size;
            }
            nUse = 0; range = false;
        }
        i += 1 + sz;
    }
    closeApp();
    if (out.modeReportId >= 0) out.modeBytes = (featBits[out.modeReportId] + 7) / 8;
    if (out.maxReportId >= 0) out.maxBytes = (featBits[out.maxReportId] + 7) / 8;
    int bestI = -1;
    for (int k = 0; k < nfound; ++k) if (bestI < 0 || found[k].n > found[bestI].n) bestI = k;
    if (bestI >= 0) {
        const Found& b = found[bestI];
        out.touch = true;
        out.contacts = b.n;
        out.reportId = b.report;
        out.count = b.count;
        for (int k = 0; k < b.n; ++k) out.c[k] = b.c[k];
        for (int k = 0; k < nfound && out.nextra < Layout::MAX_EXTRA; ++k) {
            if (k == bestI || !found[k].report || found[k].report == b.report) continue;
            Layout::Extra& e = out.extra[out.nextra++];
            e.reportId = found[k].report; e.count = found[k].count;
            e.n = found[k].n < 2 ? found[k].n : 2;
            for (int j = 0; j < e.n; ++j) e.c[j] = found[k].c[j];
        }
    } else if (out.npens) {
        // Только перо: ведём его как палец, по его отчёту.
        out.touch = true;
        out.contacts = 1;
        out.reportId = out.pens[0].reportId;
        out.c[0].x = out.pens[0].x; out.c[0].y = out.pens[0].y;
        out.c[0].tip = out.pens[0].tip.bit >= 0 ? out.pens[0].tip : out.pens[0].range;
        out.npens = 0;
    }
    if (!out.touch && pointerFieldAbs && !pointerFieldRel && px.bit >= 0 && py.bit >= 0) {
        out.absPointer = true;
        out.reportId = pRep;
        out.c[0].x = px;
        out.c[0].y = py;
        out.contacts = 1;
    }
    // Сенсор с абсолютной мышью в том же интерфейсе: мышь тоже слушаем.
    if (out.touch && out.reportId && pointerFieldAbs && px.bit >= 0 && py.bit >= 0 && pRep && pRep != out.reportId) {
        out.ptrReport = pRep; out.ptrX = px; out.ptrY = py;
        out.ptrBtn = btnRep == pRep ? out.btnBit : -1;
    }
    if (out.touch || out.absPointer) {
        int mb = inBits[out.reportId];
        for (int k = 0; k < out.npens; ++k) if (inBits[out.pens[k].reportId] > mb) mb = inBits[out.pens[k].reportId];
        for (int k = 0; k < out.nextra; ++k) if (inBits[out.extra[k].reportId] > mb) mb = inBits[out.extra[k].reportId];
        if (out.ptrReport > 0 && inBits[out.ptrReport] > mb) mb = inBits[out.ptrReport];
        out.inBytes = (mb + 7) / 8 + (out.reportId ? 1 : 0);
    }
    return out.touch || out.absPointer;
}

struct Point {
    bool down = false;
    int id = 0;
    u16 x = 0, y = 0;   // 0..65535 по диапазону устройства
};

inline u16 scale(i32 v, const Field& f) {
    i32 span = f.max - f.min;
    if (span <= 0) return 0;
    i64 t = (i64)(v - f.min) * 65535 / span;
    return (u16)(t < 0 ? 0 : t > 65535 ? 65535 : t);
}

// Точки из одного отчёта. Касания с поднятым пальцем тоже попадают сюда (down = false):
// так видно, какой палец ушёл. Возвращает число точек.
// Номера касаний перьев: свои, чтобы не путаться с пальцами.
constexpr int PEN_ID = 0xF0;
// Абсолютная мышь сенсора: одна точка, касание = левая кнопка.
constexpr int PTR_ID = 0xE8;
// Пальцы запасного сенсора без своего номера касания (Мостех, отчёт 5).
constexpr int EXTRA_ID = 0xD0;

// Касания по раскладке пальцев (главной или запасной). count - сколько касаний в отчёте.
// pending - сколько касаний кадра ещё не пришло. Кадр больше отчёта (у Мостеха больше 4
// пальцев) идёт несколькими отчётами: число касаний только в первом, в остальных 0. Как
// у Linux, в таком продолжении берём только недостающие касания, а пустые места в конце
// отчёта пропускаем: иначе пустышка с номером 0 "отпускала" бы первый палец.
inline int decodeFingers(const Contact* cs, int nc, const Field& cnt, const u8* r, int len, int idb,
                         Point* pts, int maxPts, int* frameCount, int noIdBase = 0, int* pending = nullptr) {
    int n = nc;
    if (frameCount) *frameCount = -1;
    if (cnt.bit >= 0) {
        int c = bits(r, len, idb + cnt.bit, cnt.size, false);
        if (frameCount) *frameCount = c;
        if (c > 0) {
            if (c < n) n = c;
            if (pending) *pending = c - n;
        } else if (pending && *pending > 0) {
            if (*pending < n) n = *pending;
            *pending -= n;
        }
    }
    int out = 0;
    for (int k = 0; k < n && out < maxPts; ++k) {
        const Contact& c = cs[k];
        Point p;
        p.x = scale(bits(r, len, idb + c.x.bit, c.x.size, c.x.min < 0), c.x);
        p.y = scale(bits(r, len, idb + c.y.bit, c.y.size, c.y.min < 0), c.y);
        p.id = c.id.bit >= 0 ? bits(r, len, idb + c.id.bit, c.id.size, false) : noIdBase + k;
        p.down = bits(r, len, idb + c.tip.bit, 1, false) != 0;
        pts[out++] = p;
    }
    return out;
}

// Какой путь дал точки: главный сенсор, запасной сенсор, перо, мышь сенсора.
enum Source { SRC_NONE, SRC_MAIN, SRC_EXTRA, SRC_PEN, SRC_PTR };

inline int decode(const Layout& l, const u8* r, int len, Point* pts, int maxPts, int* buttons = nullptr,
                  int* wheel = nullptr, int* frameCount = nullptr, int* source = nullptr, int* pending = nullptr) {
    int idb = 0;
    if (frameCount) *frameCount = -1;
    if (source) *source = SRC_NONE;
    if (l.reportId) {
        if (len < 1) return -1;
        if (r[0] != l.reportId) {
            if (buttons) *buttons = 0;
            if (wheel) *wheel = 0;
            for (int k = 0; k < l.nextra; ++k) {
                const Layout::Extra& e = l.extra[k];
                if (e.reportId != r[0]) continue;
                if (source) *source = SRC_EXTRA;
                return decodeFingers(e.c, e.n, e.count, r, len, 8, pts, maxPts, frameCount, EXTRA_ID + 4 * k);
            }
            if (l.ptrReport > 0 && r[0] == l.ptrReport && maxPts >= 1) {
                Point p;
                p.id = PTR_ID;
                p.x = scale(bits(r, len, 8 + l.ptrX.bit, l.ptrX.size, l.ptrX.min < 0), l.ptrX);
                p.y = scale(bits(r, len, 8 + l.ptrY.bit, l.ptrY.size, l.ptrY.min < 0), l.ptrY);
                int b = l.ptrBtn >= 0 ? bits(r, len, 8 + l.ptrBtn, 3, false) : 0;
                p.down = b & 1;
                if (buttons) *buttons = b;
                pts[0] = p;
                if (source) *source = SRC_PTR;
                return 1;
            }
            for (int k = 0; k < l.npens; ++k) {
                const Pen& pn = l.pens[k];
                if (pn.reportId != r[0] || maxPts < 1) continue;
                Point p;
                p.id = PEN_ID + k;
                p.x = scale(bits(r, len, 8 + pn.x.bit, pn.x.size, pn.x.min < 0), pn.x);
                p.y = scale(bits(r, len, 8 + pn.y.bit, pn.y.size, pn.y.min < 0), pn.y);
                p.down = bits(r, len, 8 + (pn.tip.bit >= 0 ? pn.tip.bit : pn.range.bit), 1, false) != 0;
                pts[0] = p;
                if (source) *source = SRC_PEN;
                return 1;
            }
            return -1;
        }
        idb = 8;
    }
    if (source) *source = SRC_MAIN;
    // Кнопки и колесо есть только у абсолютного указателя: у сенсора btnBit может
    // указывать в чужой отчёт (мышь рядом), его здесь не читаем.
    if (buttons) *buttons = (l.absPointer && l.btnBit >= 0) ? bits(r, len, idb + l.btnBit, 3, false) : 0;
    if (wheel) *wheel = (l.absPointer && l.wheel.bit >= 0) ? bits(r, len, idb + l.wheel.bit, l.wheel.size, true) : 0;
    if (l.touch) return decodeFingers(l.c, l.contacts, l.count, r, len, idb, pts, maxPts, frameCount, 0, pending);
    int n = l.contacts;
    int out = 0;
    for (int k = 0; k < n && out < maxPts; ++k) {
        const Contact& c = l.c[k];
        Point p;
        p.x = scale(bits(r, len, idb + c.x.bit, c.x.size, c.x.min < 0), c.x);
        p.y = scale(bits(r, len, idb + c.y.bit, c.y.size, c.y.min < 0), c.y);
        p.id = c.id.bit >= 0 ? bits(r, len, idb + c.id.bit, c.id.size, false) : k;
        p.down = l.btnBit >= 0 && (bits(r, len, idb + l.btnBit, 3, false) & 1);
        pts[out++] = p;
    }
    return out;
}

// Отчёт Feature, который переводит дигитайзер в режим multitouch (Device Mode = 2).
// buf получает номер отчёта и данные; возвращает длину или 0, если переключателя нет.
inline int modeReport(const Layout& l, u8* buf, int cap) {
    if (l.modeReportId < 0 || l.mode.bit < 0) return 0;
    int n = l.modeBytes + (l.modeReportId ? 1 : 0);
    if (n > cap || n <= 0) return 0;
    for (int i = 0; i < n; ++i) buf[i] = 0;
    int off = 0;
    if (l.modeReportId) { buf[0] = (u8)l.modeReportId; off = 8; }
    for (int i = 0; i < l.mode.size && i < 8; ++i)
        if (2 & (1 << i)) buf[(off + l.mode.bit + i) >> 3] |= (u8)(1 << ((off + l.mode.bit + i) & 7));
    return n;
}

// Что за интерфейс по описанию отчётов: клавиатура, мышь, сенсор. Нужно, чтобы из
// нескольких HID-интерфейсов брать полезный, а служебные (кнопки громкости, телефония,
// Consumer, вендорские) не записывать в клавиатуры: на Мостехе таких было "три клавиатуры".
enum Kind { KIND_KEYBOARD = 1, KIND_MOUSE = 2, KIND_TOUCH = 4 };

inline int classify(const u8* rp, int len) {
    int kinds = 0, depth = 0;
    u32 page = 0, usage = 0;
    bool haveUsage = false;
    for (int i = 0; i < len;) {
        u8 b = rp[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? rp[i + 1] : 0); continue; }
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = (b >> 4) & 0xF;
        u32 data = 0;
        for (int k = 0; k < sz && i + 1 + k < len; ++k) data |= (u32)rp[i + 1 + k] << (8 * k);
        if (type == 1 && tag == 0) page = data;
        else if (type == 2 && tag == 0 && !haveUsage) { usage = sz == 4 ? data : (page << 16) | data; haveUsage = true; }
        else if (type == 0) {
            if (tag == 10) {
                if (depth == 0 && haveUsage) {
                    if (usage == 0x00010006 || usage == 0x00010007) kinds |= KIND_KEYBOARD;
                    else if (usage == 0x00010002) kinds |= KIND_MOUSE;
                }
                ++depth;
            } else if (tag == 12 && depth > 0) --depth;
            haveUsage = false;
        }
        i += 1 + sz;
    }
    Layout l;
    if (parse(rp, len, l)) kinds |= KIND_TOUCH;
    return kinds;
}

// Приоритет при выборе интерфейса: сенсор, потом мышь, потом клавиатура.
inline int kindScore(int kinds) {
    return (kinds & KIND_TOUCH) ? 3 : (kinds & KIND_MOUSE) ? 2 : (kinds & KIND_KEYBOARD) ? 1 : 0;
}
}
