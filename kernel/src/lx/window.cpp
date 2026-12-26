// ЫвакОС - устройство /dev/yvak/window для программ Linux: разбор сообщений (open, frame,
// title) из потока записи, двойной буфер кадра, очередь событий для чтения.
#include "internal.hpp"
#include "window.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"

namespace yvak::lx {
namespace {
constexpr u32 MAX_SIDE = 8192;
constexpr int POLLIN = 1, POLLOUT = 4, POLLHUP = 16;
LxWin* g_win[MAX_LXWIN];
Lock g_winLk;

u32 rd32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }

// Заголовок сообщения собран: сколько ещё байт тела и куда их класть.
bool startBody(LxWin* w) {
    switch (w->msgType) {
        case YW_OPEN:
            w->reqW = rd32(w->hdr + 4); w->reqH = rd32(w->hdr + 8);
            w->openFlags = rd32(w->hdr + 12);
            if (w->reqW > MAX_SIDE || w->reqH > MAX_SIDE) return false;
            if (w->wantOpen) ++w->reqSeq;       // окно уже есть: это просьба о размере
            w->wantOpen = true;
            w->bodyLeft = 0;
            return true;
        case YW_FRAME: {
            u32 fw = rd32(w->hdr + 4), fh = rd32(w->hdr + 8), st = rd32(w->hdr + 12);
            if (!fw || !fh || fw > MAX_SIDE || fh > MAX_SIDE || st < fw * 4) return false;
            if (!w->stage || w->sw != fw || w->sh != fh) {
                if (w->stage) heap::kfree(w->stage);
                w->stage = static_cast<u32*>(heap::kmalloc((u64)fw * fh * 4));
                if (!w->stage) return false;
            }
            w->sw = fw; w->sh = fh; w->sstride = st;
            w->bodyLeft = (u64)st * fh; w->bodyPos = 0;
            return true;
        }
        case YW_STATE: {
            Guard g(w->lk);
            w->state = rd32(w->hdr + 4); w->progress = rd32(w->hdr + 8);
            ++w->stateSeq;
            w->bodyLeft = 0;
            return true;
        }
        case YW_FULLSCREEN: {
            w->fullscreen = rd32(w->hdr + 4) ? 1 : 0;
            ++w->fullSeq;
            w->bodyLeft = 0;
            return true;
        }
        case YW_CURSOR: {
            u32 k = rd32(w->hdr + 4);
            w->cursor = k < 8 ? k : 0;
            w->bodyLeft = 0;
            return true;
        }
        case YW_TITLE: case YW_URL: case YW_TAB: {
            u32 len = rd32(w->hdr + (w->msgType == YW_TAB ? 8 : 4));
            if (len > 4096) return false;
            w->bodyLeft = len; w->bodyPos = 0;
            return true;
        }
        case YW_OPTIONS: {
            u32 len = rd32(w->hdr + 12);
            if (len > YW_OPT_BYTES) return false;
            if (w->optStage) { heap::kfree(w->optStage); w->optStage = nullptr; }
            if (len && !(w->optStage = static_cast<char*>(heap::kmalloc(len + 1)))) return false;
            w->bodyLeft = len; w->bodyPos = 0;
            return true;
        }
        case YW_BLANK: w->bodyLeft = 0; return true;
        default: return false;
    }
}

void opaqueRow(u32* p, u64 n) {
    u64* q = reinterpret_cast<u64*>(p);
    u64 pairs = n / 2;
    for (u64 i = 0; i < pairs; ++i) q[i] |= 0xFF000000FF000000ull;
    if (n & 1) p[n - 1] |= 0xFF000000u;
}

void bodyBytes(LxWin* w, const u8* d, u64 n) {
    if (w->msgType == YW_TITLE || w->msgType == YW_URL || w->msgType == YW_TAB) {
        for (u64 i = 0; i < n; ++i, ++w->bodyPos) if (w->bodyPos < sizeof(w->tbuf) - 1) w->tbuf[w->bodyPos] = (char)d[i];
        return;
    }
    if (w->msgType == YW_OPTIONS) { memcpy(w->optStage + w->bodyPos, d, n); w->bodyPos += n; return; }
    // Кадр: строки с шагом sstride, берём первые sw пикселей каждой.
    u64 rowBytes = (u64)w->sw * 4;
    while (n) {
        u64 row = w->bodyPos / w->sstride, col = w->bodyPos % w->sstride;
        u64 take = w->sstride - col < n ? w->sstride - col : n;
        if (col < rowBytes) {
            u64 k = rowBytes - col < take ? rowBytes - col : take;
            u32* line = w->stage + row * w->sw;
            memcpy(reinterpret_cast<u8*>(line) + col, d, k);
            // Страница непрозрачна. Строку правим сразу, пока она в кеше: отдельный проход
            // по готовому кадру в 4K - это ещё 33 МБ чтения и записи на каждый кадр.
            if (col + k == rowBytes) opaqueRow(line, w->sw);
        }
        d += take; n -= take; w->bodyPos += take;
    }
}

void finishMsg(LxWin* w) {
    if (w->msgType == YW_FRAME) {
        Guard g(w->lk);
        u32* old = w->px;
        bool sameSize = w->pw == w->sw && w->ph == w->sh;
        w->px = w->stage; w->pw = w->sw; w->ph = w->sh;
        w->stage = old;                                            // второй буфер
        if (old && !sameSize) { heap::kfree(old); w->stage = nullptr; }
        ++w->frameSeq;
        if (w->frameSeq == 1) klog::f("lx: первый кадр окна, %ux%u\n", w->pw, w->ph);
    } else if (w->msgType == YW_OPTIONS) {
        Guard g(w->lk);
        char* old = w->opt;
        w->opt = w->optStage; w->optStage = nullptr;
        w->optLen = (u32)w->bodyPos;
        if (w->opt) w->opt[w->optLen] = 0;
        w->optPos = rd32(w->hdr + 4); w->optSize = rd32(w->hdr + 8);
        ++w->optSeq;
        if (old) heap::kfree(old);
    } else if (w->msgType == YW_BLANK) {
        Guard g(w->lk);
        if (w->px) heap::kfree(w->px);
        w->px = nullptr; w->pw = w->ph = 0;
        ++w->frameSeq;
    } else if (w->msgType == YW_TITLE) {
        Guard g(w->lk);
        u64 n = w->bodyPos < sizeof(w->title) - 1 ? w->bodyPos : sizeof(w->title) - 1;
        memcpy(w->title, w->tbuf, n); w->title[n] = 0;
        ++w->titleSeq;
    } else if (w->msgType == YW_TAB) {
        u32 info = rd32(w->hdr + 4);
        int idx = (int)(info & 0xFF), count = (int)((info >> 8) & 0xFF), active = (int)((info >> 16) & 0xFF);
        if (idx >= YW_MAX_TABS) return;
        if (count > YW_MAX_TABS) count = YW_MAX_TABS;
        Guard g(w->lk);
        u64 n = w->bodyPos < sizeof(w->tabs[idx].title) - 1 ? w->bodyPos : sizeof(w->tabs[idx].title) - 1;
        // Обрезка по байтам могла разрезать букву: отступаем до её начала.
        if (n < w->bodyPos) while (n && ((u8)w->tbuf[n] & 0xC0) == 0x80) --n;
        memcpy(w->tabs[idx].title, w->tbuf, n); w->tabs[idx].title[n] = 0;
        w->tabs[idx].flags = (u8)(info >> 24);
        w->tabCount = count; w->tabActive = active < count ? active : 0;
        ++w->tabSeq;
    } else if (w->msgType == YW_URL) {
        Guard g(w->lk);
        u64 n = w->bodyPos < sizeof(w->url) - 1 ? w->bodyPos : sizeof(w->url) - 1;
        memcpy(w->url, w->tbuf, n); w->url[n] = 0;
        ++w->urlSeq;
    }
}
}  // namespace

LxWin* lxWindow(int i) { return i >= 0 && i < MAX_LXWIN ? g_win[i] : nullptr; }

void lxWindowFree(int i) {
    LxWin* w;
    { Guard g(g_winLk); w = g_win[i]; g_win[i] = nullptr; }
    if (!w) return;
    if (w->px) heap::kfree(w->px);
    if (w->stage) heap::kfree(w->stage);
    if (w->opt) heap::kfree(w->opt);
    if (w->optStage) heap::kfree(w->optStage);
    heap::kfree(w);
}

void lxWindowEvent(LxWin* w, const yw_event& e) {
    Guard g(w->lk);
    if (w->en == LxWin::MAX_EV) {
        // Очередь полна: движения мыши можно выбросить, остальное нельзя.
        if (e.type == YW_EV_MOTION) return;
        w->eh = (w->eh + 1) % LxWin::MAX_EV; --w->en;
    }
    w->ev[(w->eh + w->en) % LxWin::MAX_EV] = e;
    ++w->en;
    lxKick();
}

void lxWindowText(LxWin* w, u32 type, const char* s) {
    u64 n = strlen(s);
    for (u64 off = 0; off < n || off == 0; off += 28) {
        yw_event e{};
        e.type = YW_EV_TEXT;
        e.len = (u32)(n - off < 28 ? n - off : 28);
        memcpy(e.text, s + off, e.len);
        lxWindowEvent(w, e);
        if (n == 0) break;
    }
    yw_event e{};
    e.type = type;
    lxWindowEvent(w, e);
}

Fd* windowOpen(Proc* p) {
    void* m = heap::kmalloc(sizeof(LxWin));
    if (!m) return nullptr;
    LxWin* w = new (m) LxWin();
    w->pid = p->pid;
    w->launchTag = p->launchTag;
    {
        Guard g(g_winLk);
        int slot = -1;
        for (int i = 0; i < MAX_LXWIN && slot < 0; ++i) if (!g_win[i]) slot = i;
        if (slot < 0) { heap::kfree(m); return nullptr; }
        g_win[slot] = w;
    }
    Fd* f = fdNew(FD_WINDOW);
    if (!f) { w->fdClosed = true; return nullptr; }
    f->obj = w;
    f->flags = 2;
    return f;
}

void windowClose(Fd* f) {
    if (LxWin* w = static_cast<LxWin*>(f->obj)) w->fdClosed = true;   // освободит рабочий стол
}

i64 windowWrite(Fd* f, const char* data, u64 n) {
    LxWin* w = static_cast<LxWin*>(f->obj);
    const u8* d = reinterpret_cast<const u8*>(data);
    u64 left = n;
    while (left) {
        if (w->bodyLeft) {
            u64 k = w->bodyLeft < left ? w->bodyLeft : left;
            bodyBytes(w, d, k);
            d += k; left -= k; w->bodyLeft -= k;
            if (!w->bodyLeft) { finishMsg(w); w->hdrHave = 0; w->hdrNeed = 4; }
            continue;
        }
        w->hdr[w->hdrHave++] = *d++; --left;
        if (w->hdrHave == 4) {
            w->msgType = rd32(w->hdr);
            w->hdrNeed = w->msgType == YW_OPEN || w->msgType == YW_FRAME || w->msgType == YW_OPTIONS ? 16 : w->msgType == YW_STATE ? 12 :
                         w->msgType == YW_TAB ? 12 :
                         w->msgType == YW_TITLE || w->msgType == YW_URL || w->msgType == YW_CURSOR || w->msgType == YW_FULLSCREEN || w->msgType == YW_BLANK ? 8 : 0;
            if (!w->hdrNeed) { w->hdrHave = 0; w->hdrNeed = 4; return -E_INVAL; }
        }
        if (w->hdrHave == w->hdrNeed && w->hdrHave >= 8) {
            if (!startBody(w)) { w->hdrHave = 0; w->hdrNeed = 4; return -E_INVAL; }
            if (!w->bodyLeft) { finishMsg(w); w->hdrHave = 0; w->hdrNeed = 4; }
        }
    }
    return (i64)n;
}

i64 windowRead(Task* t, Fd* f, char* data, u64 n) {
    LxWin* w = static_cast<LxWin*>(f->obj);
    if (n < sizeof(yw_event)) return -E_INVAL;
    int spins = 0;
    for (;;) {
        {
            Guard g(w->lk);
            if (w->en) {
                u64 k = 0;
                while (w->en && k + sizeof(yw_event) <= n) {
                    memcpy(data + k, &w->ev[w->eh], sizeof(yw_event));
                    w->eh = (w->eh + 1) % LxWin::MAX_EV; --w->en;
                    k += sizeof(yw_event);
                }
                return (i64)k;
            }
            if (w->uiClosed) return 0;
        }
        if (f->flags & 0x800) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

int windowPollMask(Fd* f) {
    LxWin* w = static_cast<LxWin*>(f->obj);
    Guard g(w->lk);
    return (w->en ? POLLIN : 0) | POLLOUT | (w->uiClosed ? POLLHUP | POLLIN : 0);
}
}
