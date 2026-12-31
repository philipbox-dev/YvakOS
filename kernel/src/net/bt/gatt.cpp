// ЫвакОС - Bluetooth LE: клавиатуры и мыши поверх GATT (HOGP). Ищем службу ввода, читаем
// описание отчётов, подписываемся на них.
#include "host.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 CID = 4;
constexpr u8 ERROR = 1, MTU_REQ = 2, MTU_RSP = 3, INFO_REQ = 4, INFO_RSP = 5, TYPE_REQ = 8, TYPE_RSP = 9, READ_REQ = 0x0A, READ_RSP = 0x0B,
    BLOB_REQ = 0x0C, BLOB_RSP = 0x0D, GROUP_REQ = 0x10, GROUP_RSP = 0x11, WRITE_REQ = 0x12, WRITE_RSP = 0x13, NOTIFY = 0x1B, INDICATE = 0x1D, CONFIRM = 0x1E;
constexpr u16 U_SERVICE = 0x2800, U_CHAR = 0x2803, U_CCCD = 0x2902, U_REPORT_REF = 0x2908, U_HID = 0x1812, U_MAP = 0x2A4B, U_REPORT = 0x2A4D;
constexpr u8 PROP_NOTIFY = 0x10, INPUT = 1;
enum : u8 { IDLE, MTU, SERVICES, CHARS, DESCS, MAP, REFS, SUBSCRIBE, DONE };
}

void Host::gattStart(Link& l) {
    l.gatt = Gatt(); l.descLen = 0;
    l.gatt.step = MTU; l.gatt.from = 1;
    const u8 m[3] = { MTU_REQ, 247, 0 };
    send(l, CID, m, 3);
}

// Следующий запрос текущего шага. Шаг без работы сразу уступает следующему.
void Host::gattNext(Link& l) {
    Gatt& g = l.gatt;
    u8 q[8];
    if (g.step == SERVICES) { q[0] = GROUP_REQ; wr16(q + 1, g.from); wr16(q + 3, 0xFFFF); wr16(q + 5, U_SERVICE); send(l, CID, q, 7); return; }
    if (g.step == CHARS) { q[0] = TYPE_REQ; wr16(q + 1, g.from); wr16(q + 3, g.hidTo); wr16(q + 5, U_CHAR); send(l, CID, q, 7); return; }
    if (g.step == DESCS) {
        while (g.at < g.n && (g.from > g.r[g.at].end || !g.from)) { ++g.at; g.from = g.at < g.n ? (u16)(g.r[g.at].value + 1) : 0; }
        if (g.at < g.n) { q[0] = INFO_REQ; wr16(q + 1, g.from); wr16(q + 3, g.r[g.at].end); send(l, CID, q, 5); return; }
        g.step = MAP;
    }
    if (g.step == MAP) {
        if (!g.map) { fail(l, "Устройство не рассказало, какие у него клавиши"); return; }
        q[0] = l.descLen ? BLOB_REQ : READ_REQ; wr16(q + 1, g.map); wr16(q + 3, (u32)l.descLen);
        send(l, CID, q, l.descLen ? 5 : 3);
        return;
    }
    if (g.step == REFS) {
        while (g.at < g.n && !g.r[g.at].ref) ++g.at;
        if (g.at < g.n) { q[0] = READ_REQ; wr16(q + 1, g.r[g.at].ref); send(l, CID, q, 3); return; }
        g.step = SUBSCRIBE; g.at = 0;
    }
    if (g.step == SUBSCRIBE) {
        while (g.at < g.n && !(g.r[g.at].cccd && (g.r[g.at].props & PROP_NOTIFY) && (g.r[g.at].type == INPUT || !g.r[g.at].ref))) ++g.at;
        if (g.at < g.n) { q[0] = WRITE_REQ; wr16(q + 1, g.r[g.at].cccd); wr16(q + 3, 1); send(l, CID, q, 5); return; }
        g.step = DONE;
        hidReady(l);
    }
}

void Host::gattError(Link& l) {
    Gatt& g = l.gatt;
    switch (g.step) {
        case MTU: g.step = SERVICES; break;
        case SERVICES:
            // Не ввод: соединение остаётся, просто пользоваться им пока нечем.
            if (!g.hidFrom) { g.step = DONE; l.step = Step::READY; if (ev_) ev_->changed(); return; }
            g.step = CHARS; g.from = g.hidFrom;
            break;
        case CHARS:
            if (g.n && !g.r[g.n - 1].end) g.r[g.n - 1].end = g.hidTo;          // последний отчёт тянется до конца службы
            g.step = DESCS; g.at = 0; g.from = g.n ? (u16)(g.r[0].value + 1) : 0; break;
        case DESCS: g.from = 0; break;
        case MAP:
            if (!l.descLen) { fail(l, "Устройство не рассказало, какие у него клавиши"); return; }
            g.step = REFS; g.at = 0;
            break;
        case REFS: case SUBSCRIBE: ++g.at; break;
        default: return;
    }
    gattNext(l);
}

void Host::onAtt(Link& l, const u8* p, int n) {
    Gatt& g = l.gatt;
    if (n < 1) return;
    switch (p[0]) {
        case NOTIFY: case INDICATE: {
            if (n < 3) return;
            if (p[0] == INDICATE) { const u8 c = CONFIRM; send(l, CID, &c, 1); }
            if (!l.hidUp || !l.encrypted || !ev_) return;
            for (int i = 0; i < g.n; ++i) if (g.r[i].value == rd16(p + 1)) {
                u8 r[256]; int k = 0;
                if (g.r[i].id) r[k++] = g.r[i].id;
                const int len = n - 3 < 255 ? n - 3 : 255;
                memcpy(r + k, p + 3, (usize)len);
                ev_->hidReport(index(l), r, k + len);
                return;
            }
            return;
        }
        case MTU_REQ: { const u8 r[3] = { MTU_RSP, 247, 0 }; send(l, CID, r, 3); return; }
        case MTU_RSP: if (g.step == MTU) { g.step = SERVICES; gattNext(l); } return;
        case ERROR: gattError(l); return;
        case GROUP_RSP: {
            if (g.step != SERVICES || n < 2 || p[1] < 6) return;
            u16 last = 0;
            for (int i = 2; i + p[1] <= n; i += p[1]) {
                last = rd16(p + i + 2);
                if (p[1] == 6 && rd16(p + i + 4) == U_HID && !g.hidFrom) { g.hidFrom = rd16(p + i); g.hidTo = last; }
            }
            if (g.hidFrom || last < g.from || last == 0xFFFF) { gattError(l); return; }
            g.from = (u16)(last + 1);
            gattNext(l);
            return;
        }
        case TYPE_RSP: {
            if (g.step != CHARS || n < 2 || p[1] < 7) return;
            u16 last = 0;
            for (int i = 2; i + p[1] <= n; i += p[1]) {
                const u16 decl = rd16(p + i), value = rd16(p + i + 3);
                last = decl;
                if (g.n && !g.r[g.n - 1].end) g.r[g.n - 1].end = (u16)(decl - 1);
                if (p[1] != 7) continue;
                if (rd16(p + i + 5) == U_MAP) g.map = value;
                if (rd16(p + i + 5) == U_REPORT && g.n < MAX_REPORTS) { g.r[g.n] = Report(); g.r[g.n].value = value; g.r[g.n].props = p[i + 2]; ++g.n; }
            }
            if (g.n && !g.r[g.n - 1].end && last >= g.hidTo) g.r[g.n - 1].end = g.hidTo;
            if (last < g.from || last >= g.hidTo) { gattError(l); return; }
            g.from = (u16)(last + 1);
            gattNext(l);
            return;
        }
        case INFO_RSP: {
            if (g.step != DESCS || n < 2 || g.at >= g.n) return;
            const int size = p[1] == 1 ? 4 : 18;
            u16 last = 0;
            for (int i = 2; i + size <= n; i += size) {
                last = rd16(p + i);
                if (p[1] != 1) continue;
                if (rd16(p + i + 2) == U_CCCD) g.r[g.at].cccd = last;
                if (rd16(p + i + 2) == U_REPORT_REF) g.r[g.at].ref = last;
            }
            g.from = last >= g.from ? (u16)(last + 1) : 0;
            gattNext(l);
            return;
        }
        case READ_RSP: case BLOB_RSP:
            if (g.step == MAP) {
                const int len = n - 1 < HID_DESC - l.descLen ? n - 1 : HID_DESC - l.descLen;
                memcpy(l.desc + l.descLen, p + 1, (usize)len);
                l.descLen += len;
                if (len > 0 && l.descLen < HID_DESC) { gattNext(l); return; }     // длинное описание читается кусками до пустого
                g.step = REFS; g.at = 0;
                gattNext(l);
            } else if (g.step == REFS && g.at < g.n) {
                if (n >= 3) { g.r[g.at].id = p[1]; g.r[g.at].type = p[2]; }
                ++g.at;
                gattNext(l);
            }
            return;
        case WRITE_RSP: if (g.step == SUBSCRIBE) { ++g.at; gattNext(l); } return;
        case CONFIRM: return;
        default:
            if (!(p[0] & 0x40) && !(p[0] & 1)) { const u8 r[5] = { ERROR, p[0], n >= 3 ? p[1] : (u8)0, n >= 3 ? p[2] : (u8)0, 6 }; send(l, CID, r, 5); }
    }
}
}
