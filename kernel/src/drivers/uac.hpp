// ЫвакОС - разбор дескрипторов USB Audio Class 1 (гарнитуры, USB-звуковые карты).
// Только разбор: какие альтернативные настройки есть у вывода и записи, какие частоты,
// какой блок громкости. Поток пакетов живёт в xhci.cpp. Проверяет test_uac на хосте.
#pragma once
#include "../types.h"

namespace yvak::uac {
constexpr int MAX_ALT = 6;
constexpr int MAX_RATES = 8;

struct Format {
    int alt = 0;            // номер альтернативной настройки интерфейса
    int ep = 0;             // адрес конечной точки без бита направления
    int mps = 0;            // размер пакета
    int interval = 1;       // bInterval
    int channels = 0;
    int bytes = 0;          // байт на отсчёт одного канала (2 или 3)
    int bits = 0;
    int nrates = 0;
    u32 rates[MAX_RATES] = {};
    bool continuous = false;
    u32 rmin = 0, rmax = 0;
    int sync = 0;           // 1 асинхронная, 2 адаптивная, 3 синхронная
    bool freqCtl = false;   // частоту можно задать запросом к конечной точке
};

struct Stream {
    int ifNo = -1;
    int terminal = 0;       // bTerminalLink
    int nalt = 0;
    Format alt[MAX_ALT];
};

struct Desc {
    bool audio = false;     // есть класс звука
    bool uac2 = false;      // UAC2: пока не поддерживаем, только сообщаем
    int acIf = -1;
    Stream play, cap;
    int playFu = 0, capFu = 0;   // блоки громкости (Feature Unit)
    // Что умеет каждый канал этих блоков (bmaControls): канал 0 - общий, бит 0 - глушение,
    // бит 1 - громкость. Чего нет в описании, того не просим: C-Media молчит до таймаута.
    static constexpr int FU_CH = 3;
    u8 playCtl[FU_CH] = {}, capCtl[FU_CH] = {};
    int usbInTerm = 0;           // входной терминал "USB streaming" (поток к динамику)
};

inline u32 le16(const u8* p) { return p[0] | ((u32)p[1] << 8); }
inline u32 le24(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16); }

inline bool supports(const Format& f, u32 rate) {
    if (f.continuous) return rate >= f.rmin && rate <= f.rmax;
    for (int i = 0; i < f.nrates; ++i) if (f.rates[i] == rate) return true;
    return false;
}

// Разбор полной конфигурации. Возвращает true, если нашёлся хотя бы один поток UAC1.
inline bool parse(const u8* cfg, int total, Desc& d) {
    d = Desc();
    int cls = 0, sub = 0, ifNo = -1, alt = 0;
    Stream* cur = nullptr;
    Format* fmt = nullptr;
    Format pending;
    int termLink = 0;
    // Терминалы и блоки, чтобы понять, какой блок громкости к чему относится.
    struct Unit { int id, src, type; u8 ctl[Desc::FU_CH] = {}; };
    Unit fus[8]; int nfu = 0;
    Unit its[8]; int nit = 0;
    // Все блоки с их входами: у C-Media громкость динамика стоит за микшером.
    constexpr int MAX_NODES = 24, MAX_IN = 4;
    struct Node { int id, nin, in[MAX_IN]; };
    Node nodes[MAX_NODES]; int nnode = 0;
    int usbOutTerm = 0;     // выходной терминал "USB streaming" (запись к нам)
    auto addNode = [&](int id, const u8* srcs, int n) {
        if (nnode >= MAX_NODES) return;
        Node& nd = nodes[nnode++];
        nd.id = id; nd.nin = n < MAX_IN ? n : MAX_IN;
        for (int k = 0; k < nd.nin; ++k) nd.in[k] = srcs[k];
    };
    for (int i = 0; i + 1 < total; ) {
        int len = cfg[i], type = cfg[i + 1];
        if (len < 2 || i + len > total) break;
        const u8* p = cfg + i;
        if (type == 0x04 && len >= 9) {
            cls = p[5]; sub = p[6]; ifNo = p[2]; alt = p[3];
            cur = nullptr; fmt = nullptr;
            if (cls == 1) {
                d.audio = true;
                if (p[7] == 0x20) d.uac2 = true;
                if (sub == 1 && d.acIf < 0) d.acIf = ifNo;
            }
        } else if (type == 0x24 && cls == 1 && sub == 1 && len >= 3) {
            int st = p[2];
            if (st == 2 && len >= 6 && nit < 8) its[nit++] = Unit{ p[3], 0, (int)le16(p + 4) };
            else if (st == 6 && len >= 5) {
                if (nfu < 8) {
                    Unit fu{ p[3], p[4], 0 };
                    int size = len >= 6 ? p[5] : 0;
                    for (int c = 0; size && c < Desc::FU_CH && 6 + c * size < len - 1; ++c) fu.ctl[c] = p[6 + c * size];
                    fus[nfu++] = fu;
                }
                addNode(p[3], p + 4, 1);
            } else if (st == 3 && len >= 8) {                                     // OT
                addNode(p[3], p + 7, 1);
                if (le16(p + 4) == 0x0101) usbOutTerm = p[3];
            }
            else if ((st == 4 || st == 5) && len >= 5 && 5 + p[4] <= len)      // MU, SU
                addNode(p[3], p + 5, p[4]);
        } else if (type == 0x24 && cls == 1 && sub == 2 && len >= 3 && alt > 0) {
            int st = p[2];
            if (st == 1 && len >= 4) termLink = p[3];
            if (st == 2 && len >= 8 && p[3] == 1) {
                // FORMAT_TYPE I: формат ждёт конечную точку, она скажет направление.
                pending = Format();
                pending.alt = alt;
                pending.channels = p[4]; pending.bytes = p[5]; pending.bits = p[6];
                int n = p[7];
                if (n == 0 && len >= 14) { pending.continuous = true; pending.rmin = le24(p + 8); pending.rmax = le24(p + 11); }
                for (int k = 0; k < n && k < MAX_RATES && 8 + k * 3 + 3 <= len; ++k) pending.rates[pending.nrates++] = le24(p + 8 + k * 3);
                fmt = &pending;
            }
        } else if (type == 0x05 && len >= 7 && cls == 1 && sub == 2 && alt > 0 && fmt) {
            int ea = p[2], attr = p[3];
            if ((attr & 3) == 1) {   // изохронная точка с данными (не точка обратной связи)
                bool in = ea & 0x80;
                Stream& s = in ? d.cap : d.play;
                if (s.ifNo < 0 || s.ifNo == ifNo) {
                    s.ifNo = ifNo;
                    s.terminal = termLink;
                    if (s.nalt < MAX_ALT) {
                        Format f = *fmt;
                        f.ep = ea & 0x0F;
                        f.mps = (int)(le16(p + 4) & 0x7FF);
                        f.interval = p[6] ? p[6] : 1;
                        f.sync = (attr >> 2) & 3;
                        s.alt[s.nalt++] = f;
                        cur = &s;
                    }
                }
                fmt = nullptr;
            }
        } else if (type == 0x25 && cur && len >= 4 && p[2] == 1) {
            cur->alt[cur->nalt - 1].freqCtl = p[3] & 1;
            cur = nullptr;
        }
        i += len;
    }
    // Входной терминал с типом 0x0101 (USB streaming) питает динамик. Блок громкости,
    // который берёт сигнал от него, относится к выводу; остальной первый - к записи.
    for (int k = 0; k < nit; ++k) if (its[k].type == 0x0101) d.usbInTerm = its[k].id;
    // Есть ли среди предков блока id блок anc (обход вверх, глубина ограничена от петель).
    auto feeds = [&](auto& self, int id, int anc, int depth) -> bool {
        if (!anc || depth > 8) return false;
        if (id == anc) return true;
        for (int k = 0; k < nnode; ++k)
            if (nodes[k].id == id)
                for (int j = 0; j < nodes[k].nin; ++j)
                    if (self(self, nodes[k].in[j], anc, depth + 1)) return true;
        return false;
    };
    for (int k = 0; k < nfu; ++k) {
        bool fromUsb = feeds(feeds, fus[k].src, d.usbInTerm, 0);
        bool toUsb = feeds(feeds, usbOutTerm, fus[k].id, 0);
        if (fromUsb && !d.playFu) d.playFu = fus[k].id;
        else if (!fromUsb && toUsb && !d.capFu) d.capFu = fus[k].id;
    }
    // Запасной путь для простых описаний без выходного терминала USB.
    if (!d.capFu)
        for (int k = 0; k < nfu; ++k)
            if (fus[k].id != d.playFu && !feeds(feeds, fus[k].src, d.usbInTerm, 0)) { d.capFu = fus[k].id; break; }
    if (!d.playFu && nfu == 1 && d.play.nalt && !d.cap.nalt) { d.playFu = d.capFu; d.capFu = 0; }
    for (int k = 0; k < nfu; ++k)
        for (int c = 0; c < Desc::FU_CH; ++c) {
            if (fus[k].id == d.playFu) d.playCtl[c] = fus[k].ctl[c];
            if (fus[k].id == d.capFu) d.capCtl[c] = fus[k].ctl[c];
        }
    return d.play.nalt > 0 || d.cap.nalt > 0;
}

// Лучшая настройка для частоты 48 кГц (или 44.1, если 48 нет): стерео лучше моно,
// 16 бит лучше 24 (меньше переводить). Возвращает индекс и частоту.
inline int pick(const Stream& s, u32& rate) {
    static const u32 want[] = { 48000, 44100, 32000, 96000, 16000 };
    for (u32 r : want) {
        int best = -1, bestScore = -1;
        for (int i = 0; i < s.nalt; ++i) {
            const Format& f = s.alt[i];
            if (!supports(f, r) || (f.bytes != 2 && f.bytes != 3) || f.channels < 1 || f.channels > 2) continue;
            int score = (f.channels == 2 ? 4 : 0) + (f.bytes == 2 ? 2 : 1);
            if (score > bestScore) { bestScore = score; best = i; }
        }
        if (best >= 0) { rate = r; return best; }
    }
    return -1;
}
}
